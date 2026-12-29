#include "columns.h"
#include "window_fixture.h"

/// The view "Columns", and what is shown of a file beside its name.
class ColumnsTest : public WindowFixture {
    Q_OBJECT

private slots:
    void init() {
        begin();
        make(u"a/one/deep"_s);
        make(u"a/two"_s);
        make(u"b"_s);
        write(u"a/one/first.txt"_s);
        write(u"a/one/second.txt"_s);
        write(u"a/file.txt"_s);
        write(u"z.txt"_s);
        open();
        m_window->resize(1500, 800);
        run("view.onePane");
        run("view.columns");
        QTRY_COMPARE(current(), u"a"_s);
    }
    void cleanup() { end(); }

    void foldersOpenToTheRight() {
        QVERIFY(!columns()->above().isEmpty());
        QTRY_COMPARE(rows(columns()->below()), QStringList({u"one"_s, u"two"_s, u"file.txt"_s}));
        key(Qt::Key_Right);
        QTRY_COMPARE(folder(), u"a"_s);
        QTRY_COMPARE(current(), u"one"_s);
        QTRY_COMPARE(rows(columns()->below()),
                     QStringList({u"deep"_s, u"first.txt"_s, u"second.txt"_s}));
        // The folder it came from stands to the left, with the cursor on the way here.
        const FileList *before = columns()->above().constLast();
        QTRY_COMPARE(rows(before), QStringList({u"a"_s, u"b"_s, u"z.txt"_s}));
        QCOMPARE(before->cursorPath(), "a");
        key(Qt::Key_Left);
        QTRY_COMPARE(folder(), QString());
        QTRY_COMPARE(current(), u"a"_s);
        QVERIFY(list()->hasFocus());
    }

    void nothingFlickersOnTheWay() {
        QTRY_COMPARE(rows(columns()->below()).size(), 3);
        key(Qt::Key_Right);
        // At the moment when the folder is there, the one before stands beside it already.
        QTRY_COMPARE(folder(), u"a"_s);
        QTRY_COMPARE(current(), u"one"_s);
        QCOMPARE(rows(columns()->above().constLast()).size(), 3);
    }

    void aFileShowsWhatIsInIt() {
        QImage picture(320, 200, QImage::Format_RGB32);
        picture.fill(Qt::red);
        QVERIFY(picture.save(at(u"b/red.png"_s)));
        put(u"b"_s);
        key(Qt::Key_Right);
        QTRY_COMPARE(current(), u"red.png"_s);
        FileInfo *info = columns()->info();
        QTRY_VERIFY(info->view()->shown() &&
                    info->view()->shown()->kind == Preview::Kind::Picture);
        QVERIFY(info->isVisible());
        QVERIFY(!columns()->below());
        QCOMPARE(info->factNamed(u"Where"_s), at(u"b"_s));
        QCOMPARE(info->factNamed(u"Access"_s).left(3), u"rw-"_s);
    }

    void aClickTakesThePaneThere() {
        QTRY_COMPARE(rows(columns()->below()).size(), 3);
        FileList *below = columns()->below();
        QTest::mouseClick(below->viewport(), Qt::LeftButton, {}, {px(80), px(6 + 34 + 10)});
        QTRY_COMPARE(folder(), u"a"_s);
        QTRY_COMPARE(current(), u"two"_s);
        QVERIFY(list()->hasFocus());
        FileList *above = columns()->above().constLast();
        QTRY_COMPARE(rows(above).size(), 3);
        QTest::mouseClick(above->viewport(), Qt::LeftButton, {}, {px(80), px(6 + 34 + 10)});
        QTRY_COMPARE(folder(), QString());
        QTRY_COMPARE(current(), u"b"_s);
    }

    void changesOnTheDiskAreSeen() {
        QTRY_COMPARE(rows(columns()->below()).size(), 3);
        write(u"a/new.txt"_s);
        QTRY_COMPARE(rows(columns()->below()).size(), 4);
        key(Qt::Key_Right);
        QTRY_COMPARE(current(), u"one"_s);
        write(u"beside.txt"_s);
        QTRY_COMPARE(rows(columns()->above().constLast()).size(), 4);
        QCOMPARE(columns()->above().constLast()->cursorPath(), "a");
    }

    void aNarrowPaneShowsTwo() {
        run("view.onePane");
        m_window->resize(1000, 700);
        QTRY_VERIFY(columns()->above().isEmpty());
        QVERIFY(columns()->below());
        QVERIFY(columns()->below()->width() > px(100));
        m_window->resize(560, 700);
        QTRY_VERIFY(!columns()->below());
        // And nothing is lost with only one.
        key(Qt::Key_Right);
        QTRY_COMPARE(current(), u"one"_s);
    }

    void theListComesBack() {
        key(Qt::Key_Right);
        QTRY_COMPARE(current(), u"one"_s);
        run("view.list");
        QVERIFY(columns()->above().isEmpty());
        QCOMPARE(current(), u"one"_s);
        QCOMPARE(list()->width(), m_window->active()->width() - 4);
        key(Qt::Key_Home);
        QCOMPARE(current(), QString());
        // Without ".." the cursor needs another place.
        run("view.columns");
        QCOMPARE(current(), u"one"_s);
    }

    void theViewStaysAfterTheNextStart() {
        m_window->close();
        m_window.reset();
        m_store = std::make_unique<Store>();
        m_window = std::make_unique<MainWindow>(*m_store);
        m_window->resize(1500, 800);
        m_window->show();
        m_window->start({}, {});
        ready();
        QCOMPARE(m_window->active()->view(), FileList::View::Columns);
        QTRY_VERIFY(columns()->below());
    }

    void searchResultsAreAList() {
        run("go.search");
        type(u"txt"_s);
        QTRY_VERIFY(m_window->active()->showsFound() && list()->lineCount() == 4);
        QCOMPARE(list()->view(), FileList::View::List);
        QVERIFY(columns()->above().isEmpty());
        key(Qt::Key_Return);
        key(Qt::Key_Escape);
        QTRY_COMPARE(list()->view(), FileList::View::Columns);
        QTRY_COMPARE(current(), u"a"_s);
    }

private:
    void run(const char *command) const {
        m_window->commands().run(QLatin1StringView(command));
    }
    void put(const QString &name) const { list()->setCursorPath(QFile::encodeName(name)); }
    void make(const QString &folder) const { QVERIFY(QDir(at({})).mkpath(folder)); }

    Columns *columns() const { return m_window->active()->columns(); }
    static QStringList rows(const FileList *list) {
        QStringList names;
        if (list && list->listing())
            for (size_t row = 0; row < list->listing()->count(); ++row)
                names.append(displayName(*list->listing()->row(row)));
        return names;
    }
    QString folder() const {
        const QString whole = readable(list()->folder());
        const QString base = at({}).chopped(at({}).endsWith(u'/') ? 1 : 0);
        return whole == base ? QString() : whole.sliced(base.size() + 1);
    }
};

QTEST_MAIN(ColumnsTest)
#include "columns_test.moc"
