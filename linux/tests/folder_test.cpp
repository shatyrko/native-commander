#include "file_info.h"
#include "file_panel.h"
#include "folder_view.h"
#include "quick_view.h"
#include "side_card.h"
#include "window_fixture.h"

#include <sys/stat.h>

/// What a folder says about itself: in Quick View, in the preview, in the inspector.
class FolderTest : public WindowFixture {
    Q_OBJECT

    using Part = FolderView::Part;

    QuickView *view() const { return m_window->findChild<QuickView *>(); }
    FolderView *page() const { return view()->panel()->view()->folderView(); }
    bool shows(const QString &name) const {
        const Preview *shown = view() ? view()->shown() : nullptr;
        return shown && shown->path == QFile::encodeName(at(name));
    }
    void click(const QRect &where) const {
        QTest::mouseClick(page()->viewport(), Qt::LeftButton, {}, where.center());
    }

private slots:
    void init() {
        begin();
        fill(u"work/README.md"_s, "# The Work\n\nIt is about **boats**.\n", 9000);
        fill(u"work/photos/summer/boat.jpg"_s, QByteArray(60'000, 'x'), 500);
        fill(u"work/photos/cat.jpg"_s, QByteArray(20'000, 'x'), 400);
        fill(u"work/letters/one.pdf"_s, QByteArray(9'000, 'x'), 300);
        fill(u"work/letters/.hidden"_s, QByteArray(1'000, 'x'), 10);
        fill(u"work/main.rs"_s, QByteArray(3'000, 'x'), 200);
        QVERIFY(QDir(at({})).mkpath(u"nothing"_s));
        QVERIFY(QDir(at({})).mkpath(u"only/folders"_s));
        fill(u"small/a.txt"_s, "abc");
        open({}, at(u"small"_s));
        put(u"work"_s);
    }
    void cleanup() { end(); }

    void spaceDescribesAFolder() {
        key(Qt::Key_Space);
        QTRY_VERIFY(shows(u"work"_s));
        QTRY_VERIFY(!page()->facts().isRunning);
        QTRY_VERIFY(page()->isVisible());
        QCOMPARE(page()->textOf(Part::Summary), formatSize(93'034) + u" | 6 files in 3 folders"_s);
        QCOMPARE(page()->textOf(Part::Inside, "photos"), u"photos | "_s + formatSize(80'000));
        QCOMPARE(page()->textOf(Part::Inside, "main.rs"), u"main.rs | "_s + formatSize(3'000));
        QCOMPARE(page()->textOf(Part::Largest, "photos/summer/boat.jpg"),
                 u"boat.jpg | photos/summer | "_s + formatSize(60'000));
        QVERIFY(page()->textOf(Part::Latest, "main.rs").startsWith(u"main.rs | directly in it"_s));
        QVERIFY(page()->rectOf(Part::Largest, "letters/one.pdf").isValid());
        QVERIFY(!page()->rectOf(Part::Latest, "letters/.hidden").isValid());
        QVERIFY(page()->rectOf(Part::Bar).isValid());
        QCOMPARE(page()->textOf(Part::Readme, "README.md"), u"README.md"_s);
        QVERIFY(!page()->rectOf(Part::Others).isValid());
    }

    void aClickGoesThere() {
        key(Qt::Key_Space);
        QTRY_VERIFY(shows(u"work"_s) && !page()->facts().isRunning);
        QTRY_VERIFY(page()->isVisible());
        click(page()->rectOf(Part::Inside, "photos"));
        QTRY_VERIFY(shows(u"work/photos"_s));
        QCOMPARE(QFile::decodeName(list()->folder()), at(u"work"_s));
        QCOMPARE(current(), u"photos"_s);
        QTRY_VERIFY(!page()->facts().isRunning);
        QCOMPARE(page()->textOf(Part::Summary), formatSize(80'000) + u" | 2 files in 1 folder"_s);
        click(page()->rectOf(Part::Largest, "summer/boat.jpg"));
        QTRY_VERIFY(shows(u"work/photos/summer/boat.jpg"_s));
        // Back out, folder by folder.
        key(Qt::Key_Backspace);
        QTRY_VERIFY(shows(u"work/photos/summer"_s));
        key(Qt::Key_Backspace);
        QTRY_VERIFY(shows(u"work/photos"_s));
        key(Qt::Key_Backspace);
        QTRY_VERIFY(shows(u"work"_s));
        QCOMPARE(QFile::decodeName(list()->folder()), m_files->path());
        key(Qt::Key_Escape);
        QTRY_VERIFY(!view());
        QTRY_VERIFY(list()->hasFocus());
        QCOMPARE(current(), u"work"_s);
    }

    void aFolderWithLittleSaysSo() {
        put(u"nothing"_s);
        key(Qt::Key_Space);
        QTRY_VERIFY(shows(u"nothing"_s) && !page()->facts().isRunning);
        QCOMPARE(page()->textOf(Part::Summary), u"This folder is empty"_s);
        QVERIFY(!page()->rectOf(Part::Bar).isValid());
        key(Qt::Key_Down);
        QTRY_VERIFY(shows(u"only"_s) && !page()->facts().isRunning);
        QCOMPARE(page()->textOf(Part::Summary), u"No files, only 1 folder"_s);
        key(Qt::Key_Down);
        QTRY_VERIFY(shows(u"small"_s) && !page()->facts().isRunning);
        QCOMPARE(page()->textOf(Part::Summary), formatSize(3) + u" | 1 file"_s);
        // One file is neither the largest nor the latest.
        QVERIFY(!page()->rectOf(Part::Latest).isValid());
    }

    void whatCannotBeReadIsSaid() {
        const QByteArray closed = QFile::encodeName(at(u"work/letters"_s));
        QCOMPARE(::chmod(closed.constData(), 0), 0);
        const bool everything = QFileInfo(at(u"work/letters/one.pdf"_s)).exists();
        key(Qt::Key_Space);
        QTRY_VERIFY(shows(u"work"_s) && !page()->facts().isRunning);
        const QString text = page()->textOf(Part::Summary);
        QCOMPARE(::chmod(closed.constData(), 0755), 0);
        if (!everything)
            QVERIFY2(text.endsWith(u"1 could not be read"_s), qPrintable(text));
    }

    void manyThingsAreSummedUp() {
        for (int i = 0; i < 30; ++i)
            fill(u"many/%1/file"_s.arg(i), QByteArray(1000 + i, 'x'));
        QTRY_VERIFY(names().contains(u"many"_s));
        put(u"many"_s);
        key(Qt::Key_Space);
        QTRY_VERIFY(shows(u"many"_s) && !page()->facts().isRunning);
        QVERIFY(page()->rectOf(Part::Inside, "29").isValid());
        QVERIFY(!page()->rectOf(Part::Inside, "2").isValid());
        quint64 rest = 0;
        for (quint64 i = 0; i < 22; ++i)
            rest += 1000 + i;
        QCOMPARE(page()->textOf(Part::Others), u"22 others | "_s + formatSize(rest));
    }

    /// A folder does not change when somebody writes into its files.
    void theReadmeIsReadAgain() {
        key(Qt::Key_Space);
        QTRY_VERIFY(shows(u"work"_s));
        QCOMPARE(view()->shown()->readme.text, u"# The Work\n\nIt is about **boats**.\n"_s);
        fill(u"work/README.md"_s, "# Something else\n");
        key(Qt::Key_Up);
        QTRY_VERIFY(!shows(u"work"_s));
        key(Qt::Key_Down);
        QTRY_VERIFY(shows(u"work"_s));
        QTRY_COMPARE(view()->shown()->readme.text, u"# Something else\n"_s);
    }

    void thePreviewGoesThereToo() {
        run("view.preview");
        const FolderView *page = m_window->preview()->view()->folderView();
        QTRY_VERIFY(page->isVisible() && !page->facts().isRunning);
        QTRY_VERIFY(page->rectOf(Part::Inside, "letters").isValid());
        QTest::mouseClick(page->viewport(), Qt::LeftButton, {},
                          page->rectOf(Part::Inside, "letters").center());
        QTRY_COMPARE(QFile::decodeName(list()->folder()), at(u"work"_s));
        QTRY_COMPARE(current(), u"letters"_s);
        QTRY_VERIFY(page->rectOf(Part::Inside, "one.pdf").isValid());
    }

    QString size(const QString &name) const {
        const Listing *listing = list()->listing();
        const auto id = listing->find(QFile::encodeName(name));
        const auto row = id ? listing->entry(*id) : std::nullopt;
        return !row ? u"(not there)"_s : row->has_size ? formatSize(row->size) : u"-"_s;
    }

    void sizesOfFoldersAreCalculated() {
        QCOMPARE(size(u"work"_s), u"-"_s);
        run("file.sizes");
        QTRY_COMPARE(size(u"work"_s), formatSize(93'034));
        QTRY_COMPARE(size(u"nothing"_s), formatSize(0));
        // Sorted by size, the rows find their places at the end.
        fill(u"big/file"_s, QByteArray(200'000, 'x'));
        QTRY_COMPARE(size(u"big"_s), u"-"_s);
        list()->sortBy(Column::Size, Qt::DescendingOrder);
        QCOMPARE(names().constFirst(), u"work"_s);
        run("file.sizes");
        QTRY_COMPARE(names().constFirst(), u"big"_s);
        QCOMPARE(size(u"big"_s), formatSize(200'000));
        // A new file in a folder makes its old size wrong.
        fill(u"big/more"_s, "x");
        fill(u"new.txt"_s, "x");
        QTRY_VERIFY(names().contains(u"new.txt"_s));
        QTRY_COMPARE(size(u"big"_s), u"-"_s);
        QCOMPARE(size(u"work"_s), formatSize(93'034));
    }

    void onlyTheSelectedOnesIfThereAreSome() {
        put(u"small"_s);
        key(Qt::Key_Insert);
        run("file.sizes");
        QTRY_COMPARE(size(u"small"_s), formatSize(3));
        QCOMPARE(size(u"work"_s), u"-"_s);
        QCOMPARE(m_window->active()->list()->listing()->marks().bytes, 3U);
    }

    void sizesCanComeByThemselves() {
        m_window.reset();
        m_store->settings.sizesCounted = true;
        open();
        QTRY_COMPARE(size(u"work"_s), formatSize(93'034));
        m_window->active()->open(QFile::encodeName(at(u"work"_s)));
        QTRY_COMPARE(size(u"photos"_s), formatSize(80'000));
        fill(u"work/letters/two.pdf"_s, QByteArray(5'000, 'x'));
        fill(u"work/other/file"_s, QByteArray(10, 'x'));
        QTRY_COMPARE(size(u"other"_s), formatSize(10));
        QTRY_COMPARE(size(u"letters"_s), formatSize(15'000));
        // While something is being counted, more comes.
        for (int number = 0; number < 5; ++number)
            fill(u"work/more%1/file"_s.arg(number), QByteArray(10, 'x'));
        for (int number = 0; number < 5; ++number)
            QTRY_COMPARE(size(u"more%1"_s.arg(number)), formatSize(10));
    }

    void theReadmeStandsBelowTheFiles() {
        QVERIFY(!list()->readme());
        m_window->active()->open(QFile::encodeName(at(u"work"_s)));
        QTRY_COMPARE(list()->readme().text, u"# The Work\n\nIt is about **boats**.\n"_s);
        QVERIFY(PaleReadme::isRoomEnough(list()->roomBelow()));
        const auto inked = [this] {
            const QImage below = list()->viewport()->grab(list()->roomBelow()).toImage();
            QSet<QRgb> colors;
            for (int y = 2; y < below.height(); ++y)
                for (int x = 0; x < below.width(); ++x)
                    colors.insert(below.pixel(x, y));
            return colors.size() > 3;
        };
        QVERIFY(inked());
        fill(u"work/README.md"_s, "New words");
        QTRY_COMPARE(list()->readme().text, u"New words"_s);
        m_window->active()->setReadmeShown(false);
        QVERIFY(!list()->readme());
        QVERIFY(!inked());
        m_window->active()->setReadmeShown(true);
        QTRY_VERIFY(list()->readme());
        m_window->active()->goUp();
        QTRY_VERIFY(!list()->readme());
    }

    void theInspectorCounts() {
        run("view.inspector");
        const FileInfo *info = m_window->inspector();
        QTRY_COMPARE(info->factNamed(u"Inside"_s), u"6 files, 3 folders"_s);
        put(u"small"_s);
        QTRY_COMPARE(info->factNamed(u"Inside"_s), u"1 file"_s);
        // On ".." it is about the folder itself, and goes along with what happens there.
        key(Qt::Key_Home);
        QTRY_COMPARE(info->factNamed(u"Inside"_s), u"7 files, 8 folders"_s);
        fill(u"new.txt"_s, "abc");
        QTRY_COMPARE(info->factNamed(u"Inside"_s), u"8 files, 8 folders"_s);
    }
};

QTEST_MAIN(FolderTest)
#include "folder_test.moc"
